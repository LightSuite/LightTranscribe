#include "ui/window.h"

#include "app_version.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <memory>
#include <thread>

namespace {
enum { kInput = 100, kFiles, kFolder, kLang, kSession, kGo, kBar, kList, kText, kCopy, kOpen };
enum { kStatus = WM_APP + 1, kItems, kBegin, kEnd, kDone };

struct Lang { const char* code; const wchar_t *es, *en; };
const Lang kLangs[] = { { "auto", L"Detectar idioma", L"Detect language" }, { "es", L"Español", L"Spanish" },
                        { "en", L"Inglés", L"English" }, { "pt", L"Portugués", L"Portuguese" },
                        { "fr", L"Francés", L"French" }, { "it", L"Italiano", L"Italian" },
                        { "de", L"Alemán", L"German" }, { "zh", L"Chino", L"Chinese" }, { "ja", L"Japonés", L"Japanese" },
                        { "ko", L"Coreano", L"Korean" }, { "ru", L"Ruso", L"Russian" } };

struct StatusMsg { std::wstring text; int percent; };
struct EndMsg { size_t index; Result result; };

struct App {
    HWND w = nullptr, status = nullptr, hint = nullptr;
    HFONT font = nullptr;
    int dpi = 96;
    std::thread worker;
    std::atomic<bool> cancel{ false };
    bool busy = false, closing = false;
    Options options;
    std::vector<Result> results;
    size_t done = 0, failed = 0;
} g;

HWND item(int id) { return GetDlgItem(g.w, id); }
int px(int v) { return MulDiv(v, g.dpi, 96); }

std::wstring text_of(HWND h)
{
    std::wstring s(size_t(GetWindowTextLengthW(h)) + 1, L'\0');
    s.resize(size_t(GetWindowTextW(h, &s[0], int(s.size()))));
    return s;
}

std::wstring crlf(const std::wstring& s)
{
    std::wstring out;
    for (wchar_t c : s) {
        if (c == L'\n')
            out.push_back(L'\r');
        if (c != L'\r')
            out.push_back(c);
    }
    return out;
}

HWND make(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0)
{
    HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, g.w, HMENU(INT_PTR(id)),
                             GetModuleHandleW(nullptr), nullptr);
    return h;
}

void set_fonts()
{
    if (g.font)
        DeleteObject(g.font);
    NONCLIENTMETRICSW m{};
    m.cbSize = sizeof m;
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0, UINT(g.dpi));
    g.font = CreateFontIndirectW(&m.lfMessageFont);
    EnumChildWindows(g.w, [](HWND h, LPARAM f) -> BOOL { SendMessageW(h, WM_SETFONT, WPARAM(f), TRUE); return TRUE; },
                     LPARAM(g.font));
}

void layout()
{
    RECT r;
    GetClientRect(g.w, &r);
    const int m = px(12), gap = px(8), row = px(28), w = r.right - 2 * m, h = r.bottom;
    int y = m;
    auto put = [](HWND c, int x, int top, int cx, int cy) { MoveWindow(c, x, top, cx < 0 ? 0 : cx, cy < 0 ? 0 : cy, TRUE); };
    put(g.hint, m, y, w, px(18));
    y += px(22);
    const int side = px(120);
    put(item(kInput), m, y, w - side - gap, px(76));
    put(item(kFiles), m + w - side, y, side, row);
    put(item(kFolder), m + w - side, y + row + gap, side, row);
    y += px(76) + gap;
    put(item(kLang), m, y + px(2), px(160), px(320));
    put(item(kSession), m + px(160) + gap, y + px(2), px(210), px(200));
    put(item(kGo), m + w - side, y, side, row);
    y += row + gap;
    put(g.status, m, y, w, px(34));
    y += px(36);
    put(item(kBar), m, y, w, px(6));
    y += px(6) + gap;
    const int bottom = h - m - row - gap;
    const int list = (bottom - y) * 2 / 5;
    put(item(kList), m, y, w, list);
    ListView_SetColumnWidth(item(kList), 0, w - px(190) - GetSystemMetricsForDpi(SM_CXVSCROLL, UINT(g.dpi)) - px(4));
    ListView_SetColumnWidth(item(kList), 1, px(190));
    y += list + gap;
    put(item(kText), m, y, w, bottom - y);
    put(item(kCopy), m, h - m - row, px(130), row);
    put(item(kOpen), m + px(130) + gap, h - m - row, px(130), row);
}

void set_busy(bool on)
{
    g.busy = on;
    for (int id : { kInput, kFiles, kFolder, kLang, kSession })
        EnableWindow(item(id), !on);
    SetWindowTextW(item(kGo), on ? tr(L"Cancelar", L"Cancel") : tr(L"Transcribir", L"Transcribe"));
    EnableWindow(item(kGo), TRUE);
}

void set_bar(int percent)
{
    HWND b = item(kBar);
    const LONG_PTR style = GetWindowLongPtrW(b, GWL_STYLE);
    const bool marquee = percent < 0;
    if (marquee != ((style & PBS_MARQUEE) != 0)) {
        SetWindowLongPtrW(b, GWL_STYLE, marquee ? style | PBS_MARQUEE : style & ~LONG_PTR(PBS_MARQUEE));
        SendMessageW(b, PBM_SETMARQUEE, marquee, 30);
    }
    if (!marquee)
        SendMessageW(b, PBM_SETPOS, WPARAM(percent), 0);
}

void add_input(const std::wstring& line)
{
    std::wstring s = text_of(item(kInput));
    if (!s.empty() && s.back() != L'\n')
        s += L"\r\n";
    SetWindowTextW(item(kInput), (s + line + L"\r\n").c_str());
}

void pick(bool folder)
{
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d))))
        return;
    d->SetOptions(FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST));
    IShellItemArray* a = nullptr;
    if (SUCCEEDED(d->Show(g.w)) && SUCCEEDED(d->GetResults(&a))) {
        DWORD n = 0;
        a->GetCount(&n);
        for (DWORD i = 0; i < n; ++i) {
            IShellItem* s = nullptr;
            PWSTR p = nullptr;
            if (SUCCEEDED(a->GetItemAt(i, &s))) {
                if (SUCCEEDED(s->GetDisplayName(SIGDN_FILESYSPATH, &p)))
                    add_input(p);
                CoTaskMemFree(p);
                s->Release();
            }
        }
        a->Release();
    }
    d->Release();
}

bool pick_cookies()
{
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = g.w;
    o.lpstrFilter = L"cookies.txt\0*.txt\0";
    o.lpstrFile = file;
    o.nMaxFile = MAX_PATH;
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o))
        return false;
    g.options.cookies = file;
    return true;
}

void send_status(const std::wstring& s, int p) { PostMessageW(g.w, kStatus, 0, LPARAM(new StatusMsg{ s, p })); }

void start()
{
    const std::vector<std::string> jobs = split_jobs(utf8(text_of(item(kInput))));
    if (jobs.empty()) {
        SetWindowTextW(g.status, tr(L"Pega un enlace o agrega un archivo.", L"Paste a link or add a file."));
        SetFocus(item(kInput));
        return;
    }
    g.options.language = kLangs[SendMessageW(item(kLang), CB_GETCURSEL, 0, 0)].code;
    g.options.session = Session(SendMessageW(item(kSession), CB_GETCURSEL, 0, 0));
    if (g.options.session == Session::File && !file_exists(g.options.cookies) && !pick_cookies())
        return;
    const bool web = any_web(jobs);
    const Missing m = missing_tools(g.options, web);
    if (m.megabytes) {
        const std::wstring q = std::wstring(tr(L"Para transcribir en tu equipo hay que descargar una sola vez:\n\n",
                                               L"To transcribe on your PC this has to be downloaded once:\n\n")) +
                               m.names + L"\n\n" + tr(L"Total: ", L"Total: ") + std::to_wstring(m.megabytes) +
                               tr(L" MB. ¿Descargar ahora?", L" MB. Download now?");
        if (MessageBoxW(g.w, q.c_str(), L"LightTranscribe", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
    }
    if (g.worker.joinable())
        g.worker.join();
    g.cancel = false;
    g.results.clear();
    g.done = g.failed = 0;
    ListView_DeleteAllItems(item(kList));
    SetWindowTextW(item(kText), L"");
    set_busy(true);
    set_bar(-1);
    g.worker = std::thread([jobs, web, o = g.options] {
        std::wstring error;
        Batch b;
        b.status = send_status;
        b.items = [](const std::vector<std::string>& l) { return SendMessageW(g.w, kItems, 0, LPARAM(&l)) != 0; };
        b.begin = [](size_t i) { PostMessageW(g.w, kBegin, WPARAM(i), 0); };
        b.end = [](size_t i, const Result& r) { PostMessageW(g.w, kEnd, 0, LPARAM(new EndMsg{ i, r })); };
        if (install_tools(o, web, g.cancel, send_status, error))
            transcribe_all(jobs, o, g.cancel, b, error);
        PostMessageW(g.w, kDone, 0, LPARAM(new std::wstring(error)));
    });
}

int selected() { return ListView_GetNextItem(item(kList), -1, LVNI_SELECTED); }

void show_selected()
{
    const int i = selected();
    std::wstring s;
    if (i >= 0 && size_t(i) < g.results.size()) {
        const Result& r = g.results[size_t(i)];
        s = r.skipped ? tr(L"Ya estaba transcrito en la carpeta de salida.", L"It was already transcribed in the output folder.")
            : r.ok    ? wide(r.text)
                      : r.error;
        if (!r.warning.empty())
            s = L"⚠ " + r.warning + L"\n\n" + s;
    }
    SetWindowTextW(item(kText), crlf(s).c_str());
    InvalidateRect(item(kText), nullptr, TRUE); // the control sometimes paints only the first lines
    EnableWindow(item(kCopy), i >= 0 && size_t(i) < g.results.size() && !g.results[size_t(i)].text.empty());
}

void copy()
{
    const int i = selected();
    if (i < 0 || size_t(i) >= g.results.size() || !g.results[size_t(i)].ok)
        return;
    const std::wstring s = crlf(wide(g.results[size_t(i)].text));
    if (!OpenClipboard(g.w))
        return;
    EmptyClipboard();
    HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * 2);
    if (m) {
        memcpy(GlobalLock(m), s.c_str(), (s.size() + 1) * 2);
        GlobalUnlock(m);
        if (!SetClipboardData(CF_UNICODETEXT, m))
            GlobalFree(m);
        else
            SetWindowTextW(g.status, tr(L"Texto copiado.", L"Text copied."));
    }
    CloseClipboard();
}

void open_folder()
{
    const int i = selected();
    if (i >= 0 && size_t(i) < g.results.size() && !g.results[size_t(i)].md.empty()) {
        PIDLIST_ABSOLUTE p = ILCreateFromPathW(g.results[size_t(i)].md.c_str());
        if (p) {
            SHOpenFolderAndSelectItems(p, 0, nullptr, 0);
            ILFree(p);
            return;
        }
    }
    make_dirs(documents_dir());
    ShellExecuteW(g.w, L"open", documents_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void set_cell(size_t row, int col, const std::wstring& s)
{
    ListView_SetItemText(item(kList), int(row), col, const_cast<wchar_t*>(s.c_str()));
}

void create()
{
    g.dpi = int(GetDpiForWindow(g.w));
    g.hint = make(L"STATIC", tr(L"Enlaces, listas, canales o archivos, uno por línea:", L"Links, lists, channels or files, one per line:"), 0, 0);
    HWND in = make(L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, kInput, WS_EX_CLIENTEDGE);
    SendMessageW(in, EM_SETLIMITTEXT, 4 << 20, 0);
    make(L"BUTTON", tr(L"&Archivos...", L"&Files..."), WS_TABSTOP, kFiles);
    make(L"BUTTON", tr(L"&Carpeta...", L"F&older..."), WS_TABSTOP, kFolder);
    HWND lang = make(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, kLang);
    for (const Lang& l : kLangs)
        SendMessageW(lang, CB_ADDSTRING, 0, LPARAM(tr(l.es, l.en)));
    SendMessageW(lang, CB_SETCURSEL, 0, 0);
    HWND ses = make(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, kSession);
    for (const wchar_t* s : { tr(L"Sin iniciar sesión", L"Without a session"), tr(L"Sesión: Firefox", L"Session: Firefox"),
                              tr(L"Sesión: cookies.txt...", L"Session: cookies.txt...") })
        SendMessageW(ses, CB_ADDSTRING, 0, LPARAM(s));
    SendMessageW(ses, CB_SETCURSEL, 0, 0);
    make(L"BUTTON", tr(L"Transcribir", L"Transcribe"), WS_TABSTOP | BS_DEFPUSHBUTTON, kGo);
    g.status = make(L"STATIC", tr(L"Listo.", L"Ready."), SS_NOPREFIX, 0);
    make(PROGRESS_CLASSW, L"", 0, kBar);
    HWND list = make(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, kList, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    LVCOLUMNW c{};
    c.mask = LVCF_TEXT;
    c.pszText = const_cast<wchar_t*>(L"Video");
    ListView_InsertColumn(list, 0, &c);
    c.pszText = const_cast<wchar_t*>(tr(L"Estado", L"State"));
    ListView_InsertColumn(list, 1, &c);
    HWND text = make(L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY, kText, WS_EX_CLIENTEDGE);
    SendMessageW(text, EM_SETLIMITTEXT, 0, 0);
    make(L"BUTTON", tr(L"Copiar &texto", L"Copy &text"), WS_TABSTOP | WS_DISABLED, kCopy);
    make(L"BUTTON", tr(L"Abrir car&peta", L"Open fol&der"), WS_TABSTOP, kOpen);
    set_fonts();
    layout();
    DragAcceptFiles(g.w, TRUE);
}

LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    switch (m) {
    case WM_CREATE:
        g.w = w;
        create();
        return 0;
    case WM_SIZE:
        layout();
        return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(b)->ptMinTrackSize = { px(600), px(520) };
        return 0;
    case WM_DPICHANGED: {
        g.dpi = HIWORD(a);
        const RECT* r = reinterpret_cast<RECT*>(b);
        set_fonts();
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP d = HDROP(a);
        for (UINT i = 0, n = g.busy ? 0 : DragQueryFileW(d, UINT(-1), nullptr, 0); i < n; ++i) {
            std::wstring p(size_t(DragQueryFileW(d, i, nullptr, 0)) + 1, L'\0');
            p.resize(DragQueryFileW(d, i, &p[0], UINT(p.size())));
            add_input(p);
        }
        DragFinish(d);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(a)) {
        case kFiles: pick(false); break;
        case kFolder: pick(true); break;
        case kCopy: copy(); break;
        case kOpen: open_folder(); break;
        case kSession:
            if (HIWORD(a) == CBN_SELCHANGE && SendMessageW(item(kSession), CB_GETCURSEL, 0, 0) == int(Session::File) && !pick_cookies())
                SendMessageW(item(kSession), CB_SETCURSEL, 0, 0);
            break;
        case kGo:
            if (!g.busy) {
                start();
            } else {
                g.cancel = true;
                EnableWindow(item(kGo), FALSE);
                SetWindowTextW(g.status, tr(L"Cancelando...", L"Cancelling..."));
            }
            break;
        }
        return 0;
    case WM_NOTIFY:
        if (reinterpret_cast<NMHDR*>(b)->idFrom == kList && reinterpret_cast<NMHDR*>(b)->code == LVN_ITEMCHANGED &&
            (reinterpret_cast<NMLISTVIEW*>(b)->uChanged & LVIF_STATE))
            show_selected();
        return 0;
    case kStatus: {
        std::unique_ptr<StatusMsg> s(reinterpret_cast<StatusMsg*>(b));
        if (g.cancel)
            return 0;
        std::wstring t = s->text;
        if (g.results.size() > 1)
            t = std::to_wstring(g.done + 1) + L"/" + std::to_wstring(g.results.size()) + L"  " + t;
        if (s->percent >= 0)
            t += L"  " + std::to_wstring(s->percent) + L" %";
        SetWindowTextW(g.status, t.c_str());
        set_bar(s->percent);
        return 0;
    }
    case kItems: {
        const auto& l = *reinterpret_cast<const std::vector<std::string>*>(b);
        if (l.size() > 50) {
            const std::wstring q = std::to_wstring(l.size()) + tr(L" videos. ¿Transcribir todos?\n\nPuedes cancelar y seguir otro día: lo hecho no se repite.",
                                                                  L" videos. Transcribe them all?\n\nYou can cancel and go on another day: what is done is not repeated.");
            if (MessageBoxW(w, q.c_str(), L"LightTranscribe", MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 0;
        }
        g.results.assign(l.size(), Result());
        SendMessageW(item(kList), WM_SETREDRAW, FALSE, 0);
        for (size_t i = 0; i < l.size(); ++i) {
            const std::wstring s = wide(l[i]);
            LVITEMW v{};
            v.mask = LVIF_TEXT;
            v.iItem = int(i);
            v.pszText = const_cast<wchar_t*>(s.c_str());
            ListView_InsertItem(item(kList), &v);
        }
        SendMessageW(item(kList), WM_SETREDRAW, TRUE, 0);
        return 1;
    }
    case kBegin:
        set_cell(size_t(a), 1, tr(L"En curso", L"Working"));
        ListView_EnsureVisible(item(kList), int(a), FALSE);
        return 0;
    case kEnd: {
        std::unique_ptr<EndMsg> e(reinterpret_cast<EndMsg*>(b));
        const Result& r = e->result;
        ++g.done;
        g.failed += !r.ok;
        std::wstring s = r.skipped ? tr(L"Ya estaba hecho", L"Already done") : r.ok ? tr(L"Listo", L"Done") : tr(L"Falló", L"Failed");
        if (r.ok && !r.skipped)
            s += L" (" + wide(clock_text((long long)(r.data.seconds * 1000))) + (r.warning.empty() ? L")" : L") ⚠");
        if (!r.data.title.empty())
            set_cell(e->index, 0, wide(r.data.title));
        set_cell(e->index, 1, s);
        const size_t at = e->index;
        g.results[at] = std::move(e->result);
        if (selected() < 0) {
            ListView_SetItemState(item(kList), int(at), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        } else if (selected() == int(at)) {
            show_selected();
        }
        return 0;
    }
    case kDone: {
        std::unique_ptr<std::wstring> e(reinterpret_cast<std::wstring*>(b));
        set_busy(false);
        set_bar(0);
        if (g.closing) {
            DestroyWindow(w);
            return 0;
        }
        std::wstring s = g.cancel ? std::wstring(tr(L"Cancelado.", L"Cancelled.")) : *e;
        if (s.empty() && g.done)
            s = std::to_wstring(g.done - g.failed) + tr(L" listos, ", L" done, ") + std::to_wstring(g.failed) +
                tr(L" con error. Guardado en Documentos\\LightTranscribe.", L" failed. Saved in Documents\\LightTranscribe.");
        size_t missing = g.failed;
        for (size_t i = 0; i < g.results.size(); ++i)
            if (g.results[i].input.empty()) { // it was not started
                set_cell(i, 1, tr(L"Pendiente", L"Not done"));
                ++missing;
            }
        if (missing && g.results.size() > 1 && e->empty())
            s += tr(L" Pendientes: ", L" Missing: ") + std::to_wstring(missing) +
                 tr(L". Pulsa Transcribir para procesar solo lo que falta.", L". Press Transcribe to process only what is missing.");
        SetWindowTextW(g.status, s.empty() ? tr(L"Listo.", L"Ready.") : s.c_str());
        InvalidateRect(g.status, nullptr, TRUE);
        FlashWindow(w, GetForegroundWindow() != w);
        return 0;
    }
    case WM_CLOSE:
        if (g.busy) { // the worker ends first: it may be waiting for this window
            g.cancel = true;
            g.closing = true;
            ShowWindow(w, SW_HIDE);
            return 0;
        }
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, a, b);
}
} // namespace

int run_window(HINSTANCE app, int show, const std::vector<std::wstring>& files)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX ic{ sizeof ic, ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&ic);
    WNDCLASSEXW c{};
    c.cbSize = sizeof c;
    c.lpfnWndProc = proc;
    c.hInstance = app;
    c.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    c.hIcon = LoadIconW(app, MAKEINTRESOURCEW(1));
    c.hbrBackground = HBRUSH(COLOR_BTNFACE + 1);
    c.lpszClassName = L"LightTranscribe";
    RegisterClassExW(&c);
    const UINT dpi = GetDpiForSystem();
    HWND w = CreateWindowExW(0, c.lpszClassName, L"LightTranscribe " APP_VERSION, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(780, int(dpi), 96), MulDiv(660, int(dpi), 96), nullptr,
                             nullptr, app, nullptr);
    if (!w)
        return 1;
    for (const std::wstring& f : files)
        add_input(f);
    ShowWindow(w, show);
    SetFocus(item(kInput));
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(w, &m))
            continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (g.worker.joinable())
        g.worker.join();
    CoUninitialize();
    return 0;
}
