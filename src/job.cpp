#include "job.h"

#include "core/ogg.h"

#include <algorithm>

namespace {
// Everything that is fixed is pinned by SHA-256. yt-dlp is not: sites change and only the latest one works, so
// it is checked against the list of its own release.
struct Tool {
    const wchar_t* name;
    const wchar_t* url;
    const char* sha256;
    int megabytes;
};
const Tool kCuda = { L"whisper.cpp (NVIDIA)",
                     L"https://github.com/ggml-org/whisper.cpp/releases/download/b5907/whisper-bin-win-cuda-12.4.0-x64.zip",
                     "34f872ce724ca1ff0a4afca481853e5ee74250f8cb22153e499f953562846039", 736 };
const Tool kCpu = { L"whisper.cpp",
                    L"https://github.com/ggml-org/whisper.cpp/releases/download/b5907/whisper-bin-x64.zip",
                    "ecca07b277d943e9b9f4712856a144b857271a6b333104e511e1988e80db582b", 9 };
const Tool kModel = { L"Whisper large-v3-turbo",
                      L"https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin",
                      "394221709cd5ad1f40c46e6031ca61bce88931e6e088c188294c6d5a55ffa7e2", 574 };
const Tool kVad = { L"Silero VAD", L"https://huggingface.co/ggml-org/whisper-vad/resolve/main/ggml-silero-v6.2.0.bin",
                    "2aa269b785eeb53a82983a20501ddf7c1d9c48e33ab63a41391ac6c9f7fb6987", 1 };
const Tool kDeno = { L"Deno", L"https://github.com/denoland/deno/releases/download/v2.9.10/deno-x86_64-pc-windows-msvc.zip",
                     "a450f28de01bcad49005eb4a1963883e871c19a0a1f642292882e5d079f3482d", 44 };
const wchar_t* const kYtDlp = L"https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe";
const wchar_t* const kYtDlpSums = L"https://github.com/yt-dlp/yt-dlp/releases/latest/download/SHA2-256SUMS";

std::wstring tools() { return data_dir() + L"\\tools"; }

bool nvidia()
{
    wchar_t s[MAX_PATH];
    const UINT n = GetSystemDirectoryW(s, MAX_PATH);
    return n && n < MAX_PATH && file_exists(std::wstring(s) + L"\\nvcuda.dll");
}
bool use_cuda(const Options& o) { return !o.cpu && nvidia(); }
std::wstring engine_dir(bool cuda) { return tools() + (cuda ? L"\\whisper-b5907-cuda" : L"\\whisper-b5907-cpu"); }
std::wstring engine_exe(bool cuda)
{
    for (const wchar_t* sub : { L"\\Release\\whisper-cli.exe", L"\\whisper-cli.exe" })
        if (file_exists(engine_dir(cuda) + sub))
            return engine_dir(cuda) + sub;
    return std::wstring();
}
std::wstring model_path() { return tools() + L"\\ggml-large-v3-turbo-q5_0.bin"; }
std::wstring vad_path() { return tools() + L"\\ggml-silero-v6.2.0.bin"; }
std::wstring ytdlp_path() { return tools() + L"\\yt-dlp.exe"; }
std::wstring deno_path()
{
    const std::wstring own = tools() + L"\\deno\\deno.exe";
    return file_exists(own) ? own : find_in_path(L"deno.exe");
}

// The package for NVIDIA also works on the processor: nothing else is downloaded if it is already here.
bool cuda_package(const Options& o) { return use_cuda(o) || (engine_exe(false).empty() && !engine_exe(true).empty()); }

bool get(const Tool& t, const std::wstring& dest, const std::atomic<bool>& cancel, const Status& status, std::wstring& error)
{
    const std::wstring what = std::wstring(tr(L"Descargando ", L"Downloading ")) + t.name;
    status(what, 0);
    if (download(t.url, dest, t.sha256, cancel, [&](int p) { status(what, p); }, error))
        return true;
    error = std::wstring(t.name) + L": " + error;
    return false;
}

bool get_zip(const Tool& t, const std::wstring& dir, const std::atomic<bool>& cancel, const Status& status, std::wstring& error)
{
    const std::wstring zip = dir + L".zip", fresh = dir + L".new";
    if (!get(t, zip, cancel, status, error))
        return false;
    status(std::wstring(tr(L"Descomprimiendo ", L"Extracting ")) + t.name, -1);
    remove_tree(fresh);
    remove_tree(dir);
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    bool ok = make_dirs(fresh);
    if (ok) {
        // tar reads its arguments in the code page of the system: names from the tools folder, without the one of the user.
        const std::wstring name = dir.substr(tools().size() + 1);
        const RunResult r = run(std::wstring(sys) + L"\\tar.exe", { L"-xf", name + L".zip", L"-C", name + L".new" }, tools(), cancel, nullptr);
        ok = r.started && r.code == 0 && MoveFileExW(fresh.c_str(), dir.c_str(), 0);
    }
    DeleteFileW(zip.c_str());
    if (!ok) {
        remove_tree(fresh);
        error = std::wstring(t.name) + tr(L": no se pudo descomprimir.", L": could not be extracted.");
    }
    return ok;
}

bool get_ytdlp(const std::atomic<bool>& cancel, const Status& status, std::wstring& error)
{
    const std::wstring what = tr(L"Descargando yt-dlp", L"Downloading yt-dlp");
    status(what, 0);
    std::string sums;
    if (!download_text(kYtDlpSums, sums, cancel, error))
        return false;
    const std::string hash = find_sha256(sums, "yt-dlp.exe");
    if (hash.empty()) {
        error = tr(L"yt-dlp: no se encontró su SHA-256.", L"yt-dlp: its SHA-256 was not found.");
        return false;
    }
    return download(kYtDlp, ytdlp_path(), hash, cancel, [&](int p) { status(what, p); }, error);
}

struct WorkDir {
    std::wstring path;
    WorkDir()
    {
        static std::atomic<int> count{ 0 };
        path = data_dir() + L"\\work\\" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++count);
        remove_tree(path);
        make_dirs(path);
    }
    ~WorkDir()
    {
        remove_tree(path);
        for (int i = 0; i < 40 && dir_exists(path); ++i) { // what was just stopped may still have files open
            Sleep(50);
            remove_tree(path);
        }
    }
};

// What a copy of the program left when it was closed by force: its number is the start of the name.
void clean_old_work()
{
    const std::wstring root = data_dir() + L"\\work";
    for (const std::wstring& d : list_dirs(root)) {
        const DWORD pid = wcstoul(d.c_str(), nullptr, 10);
        HANDLE p = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
        const bool alive = p && WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
        if (p)
            CloseHandle(p);
        if (!alive)
            remove_tree(root + L"\\" + d);
    }
}

void save_log(const std::string& text)
{
    const std::wstring p = data_dir() + L"\\last-error.log";
    DeleteFileW(p.c_str());
    write_new_file(p, text);
}

std::string last_error_line(const std::string& out)
{
    const size_t at = out.rfind("ERROR:");
    if (at == std::string::npos)
        return std::string();
    return trim(out.substr(at + 6, out.find('\n', at) - at - 6));
}

std::wstring explain(const std::string& line)
{
    std::wstring s;
    switch (classify_fetch_error(line)) {
    case FetchError::NeedsSession:
        s = tr(L"El sitio pide iniciar sesión. Entra a tu cuenta en Firefox y elige Sesión: Firefox, o usa un cookies.txt.",
               L"The site asks for a login. Sign in with Firefox and choose Session: Firefox, or use a cookies.txt.");
        break;
    case FetchError::CookiesLocked:
        s = tr(L"No se pudieron leer las cookies del navegador.", L"The cookies of the browser could not be read.");
        break;
    case FetchError::Unsupported: s = tr(L"No se encontró un video en ese enlace.", L"No video was found in that link."); break;
    case FetchError::Unavailable: s = tr(L"El video ya no está disponible.", L"The video is not available."); break;
    case FetchError::Network: s = tr(L"No se pudo conectar con el sitio.", L"Could not connect to the site."); break;
    default: s = tr(L"No se pudo descargar el video.", L"The video could not be downloaded.");
    }
    return line.empty() ? s : s + L"\n" + wide(line.substr(0, 400));
}

// Sites change often, and a new yt-dlp is the usual cure. At most once a day.
bool renew_ytdlp(FetchError e, const std::atomic<bool>& cancel, const Status& status)
{
    std::wstring ignored;
    return e != FetchError::Network && e != FetchError::Unavailable && e != FetchError::CookiesLocked &&
           file_age_hours(ytdlp_path()) >= 24 && get_ytdlp(cancel, status, ignored);
}

bool add_session(const Options& o, const std::wstring& work, std::vector<std::wstring>& a, std::wstring& error)
{
    if (o.session == Session::Firefox)
        a.insert(a.end(), { L"--cookies-from-browser", L"firefox" });
    if (o.session == Session::File) {
        // yt-dlp writes the cookies back when it ends: give it a copy, that can be written.
        const std::wstring copy = work + L"\\session.txt";
        if (!CopyFileW(o.cookies.c_str(), copy.c_str(), TRUE)) {
            error = tr(L"No se pudo leer el archivo de cookies.", L"The cookies file could not be read.");
            return false;
        }
        SetFileAttributesW(copy.c_str(), FILE_ATTRIBUTE_NORMAL);
        a.insert(a.end(), { L"--cookies", copy });
    }
    return true;
}

bool fetch(const std::string& url, const Options& o, const std::wstring& work, std::wstring& file, Result& res,
           const std::atomic<bool>& cancel, const Status& status)
{
    std::vector<std::wstring> a = {
        L"--ignore-config", L"--no-plugin-dirs", L"--no-playlist", L"-I", L"1", L"--no-simulate", L"--progress", L"--newline",
        L"--color", L"never", L"--encoding", L"utf-8", L"--socket-timeout", L"30", L"--no-mtime", L"--no-cache-dir",
        // Sound that Windows opens by itself; the whole video only if there is nothing else.
        L"-f", L"ba[ext=m4a]/ba[acodec^=mp4a]/ba/b[ext=mp4]/b",
        L"--match-filters", L"!is_live & !is_upcoming",
        L"--progress-template", L"download:LTP %(progress._percent_str)s",
        L"--print", L"before_dl:LTT %(title)j", L"--print", L"before_dl:LTN %(playlist_count)s",
        L"--print", L"before_dl:LTA %(uploader)j", L"--print", L"before_dl:LTD %(upload_date)s",
        L"-P", work, L"-o", L"media.%(ext)s" };
    const std::wstring deno = deno_path();
    if (!deno.empty())
        a.insert(a.end(), { L"--js-runtimes", L"deno:" + deno });
    if (!add_session(o, work, a, res.error))
        return false;
    a.insert(a.end(), { L"--", wide(url) }); // nothing after "--" is an option

    std::string log;
    for (int attempt = 0; attempt < 2 && !cancel; ++attempt) {
        const std::wstring what = tr(L"Descargando el audio", L"Downloading the audio");
        status(what, -1);
        const RunResult r = run(ytdlp_path(), a, work, cancel, [&](const std::string& l) {
            if (l.compare(0, 4, "LTP ") == 0) {
                status(what, find_percent(l));
            } else if (l.compare(0, 4, "LTT ") == 0) {
                json_unquote(l.substr(4), res.data.title);
            } else if (l.compare(0, 4, "LTA ") == 0) {
                json_unquote(l.substr(4), res.data.author);
            } else if (l.compare(0, 4, "LTD ") == 0) {
                res.data.date = iso_date(l.substr(4));
            } else if (l.compare(0, 4, "LTN ") == 0 && atoi(l.c_str() + 4) > 1) {
                res.warning = tr(L"El enlace tiene varios videos: se transcribió solo el primero.",
                                 L"The link has several videos: only the first one was transcribed.");
            }
        });
        if (cancel)
            break;
        log = r.output;
        if (r.started && r.code == 0) {
            for (const std::wstring& f : list_files(work))
                if (f.compare(0, 6, L"media.") == 0 && f.find(L".part") == std::wstring::npos)
                    file = work + L"\\" + f;
            if (!file.empty())
                return true;
            res.error = tr(L"No hay nada que descargar: puede ser una transmisión en vivo o un estreno futuro.",
                           L"There is nothing to download: it may be a live stream or a future premiere.");
            save_log(log);
            return false;
        }
        const std::string line = last_error_line(log);
        res.error = r.started ? explain(line) : tr(L"No se pudo iniciar yt-dlp.", L"yt-dlp could not be started.");
        const FetchError e = classify_fetch_error(line);
        res.needs_session = e == FetchError::NeedsSession;
        if (attempt || !renew_ytdlp(e, cancel, status))
            break;
    }
    if (cancel)
        res.error = tr(L"Cancelado.", L"Cancelled.");
    else
        save_log(log);
    return false;
}

bool save(const std::wstring& dir, const std::string& srt, Result& res)
{
    if (!make_dirs(dir))
        return false;
    const std::string name = safe_file_name(res.data.title);
    for (int i = 1; i < 1000; ++i) {
        const std::wstring base = dir + L"\\" + wide(name) + (i > 1 ? L" (" + std::to_wstring(i) + L")" : L"");
        if (file_exists(base + L".md") || file_exists(base + L".srt"))
            continue;
        res.md = base + L".md";
        res.srt = base + L".srt";
        return write_new_file(res.md, to_markdown(res.data)) && write_new_file(res.srt, srt) &&
               append_file(dir + L"\\transcripts.jsonl", to_json_line(res.data));
    }
    return false;
}
std::wstring out_dir(const Options& o) { return o.out_dir.empty() ? documents_dir() : o.out_dir; }

bool expand(const std::string& input, const Options& o, std::vector<std::string>& out, const std::atomic<bool>& cancel,
            const Status& status, std::wstring& error)
{
    if (is_collection_url(input)) {
        const WorkDir work;
        std::vector<std::wstring> a = { L"--ignore-config", L"--no-plugin-dirs", L"--flat-playlist", L"--color", L"never",
                                        L"--no-cache-dir", L"--socket-timeout", L"30", L"--print", L"LTU %(url)j" };
        if (!add_session(o, work.path, a, error))
            return false;
        a.insert(a.end(), { L"--", wide(input) });
        const size_t before = out.size();
        for (int attempt = 0; attempt < 2 && !cancel; ++attempt) {
            status(tr(L"Leyendo la lista de videos", L"Reading the list of videos"), -1);
            const RunResult r = run(ytdlp_path(), a, work.path, cancel, [&](const std::string& l) {
                std::string u;
                if (l.compare(0, 4, "LTU ") == 0 && json_unquote(l.substr(4), u) && is_web_url(u) && !is_collection_url(u))
                    out.push_back(u);
            });
            if (cancel || out.size() > before)
                break;
            const std::string line = last_error_line(r.output);
            if (!attempt && renew_ytdlp(classify_fetch_error(line), cancel, status))
                continue;
            error = explain(line);
            save_log(r.output);
            break;
        }
        return out.size() > before;
    }
    if (!is_web_url(input) && dir_exists(wide(input))) {
        std::string dir = utf8(full_path(wide(input)));
        while (dir.size() > 3 && (dir.back() == '\\' || dir.back() == '/'))
            dir.pop_back();
        const size_t before = out.size();
        for (const std::wstring& f : list_files(wide(dir)))
            if (is_media_name(utf8(f)))
                out.push_back(dir + "\\" + utf8(f));
        if (out.size() == before)
            error = tr(L"No hay videos ni audios en esa carpeta.", L"There are no videos or sounds in that folder.");
        return out.size() > before;
    }
    // The whole path: it is what tells later that a file is already done.
    out.push_back(is_web_url(input) || !file_exists(wide(input)) ? input : utf8(full_path(wide(input))));
    return true;
}

// A sound that is ready for whisper in the work folder.
struct Ready {
    size_t index = 0;          // in the list of the batch
    std::wstring name = L"1";  // of its files, without extension
    bool vorbis = false;
    ULONGLONG used = 0;        // milliseconds
    bool done = false;
    Result res;
    std::wstring file() const { return name + (vorbis ? L".ogg" : L".wav"); }
};

void warn(Result& res, const wchar_t* text) { res.warning += (res.warning.empty() ? L"" : L" ") + std::wstring(text); }

std::wstring working(bool cuda)
{
    return cuda ? tr(L"Transcribiendo (GPU)", L"Transcribing (GPU)") : tr(L"Transcribiendo (CPU, más lento)", L"Transcribing (CPU, slower)");
}

// Gets the video if it is a link, and its sound. False with the error in the result.
bool prepare(const std::string& input, const Options& o, const std::wstring& work, Ready& it, const std::atomic<bool>& cancel,
             const Status& status)
{
    Result& res = it.res;
    res.input = res.data.source = input;
    const ULONGLONG begin = GetTickCount64();
    std::wstring media;
    if (is_web_url(input)) {
        if (!fetch(input, o, work, media, res, cancel, status))
            return false;
    } else {
        media = wide(input);
        if (!file_exists(media)) {
            res.error = tr(L"No es un enlace http(s) ni un archivo que exista.", L"It is not an http(s) link or a file that exists.");
            return false;
        }
        const size_t slash = media.find_last_of(L"\\/");
        const std::wstring name = slash == std::wstring::npos ? media : media.substr(slash + 1);
        res.data.title = utf8(name.substr(0, name.rfind(L'.')));
    }

    const std::wstring preparing = tr(L"Preparando el audio", L"Preparing the audio");
    status(preparing, 0);
    it.vorbis = ogg_kind(media) == OggKind::Vorbis; // whisper reads it by itself, and Windows does not
    const std::wstring sound = work + L"\\" + it.file();
    if (it.vorbis ? !CopyFileW(media.c_str(), sound.c_str(), FALSE)
                  : !decode_to_wav(media, sound, res.data.seconds, cancel, [&](int p) { status(preparing, p); }, res.error)) {
        if (res.error.empty())
            res.error = tr(L"No se pudo leer el archivo.", L"The file could not be read.");
        return false;
    }
    std::string all;
    if (it.vorbis && read_file(sound, all) && OggReader(reinterpret_cast<const uint8_t*>(all.data()), all.size()).next_link())
        warn(res, tr(L"El archivo tiene varias grabaciones seguidas: se transcribió solo la primera.",
                     L"The file has several recordings one after the other: only the first one was transcribed."));
    it.used = GetTickCount64() - begin;
    return true;
}

// whisper cannot open a model with accents in its path: it gets another name of the same file, in the work folder.
std::wstring model_argument(const std::wstring& model, const std::wstring& work)
{
    if (std::all_of(model.begin(), model.end(), [](wchar_t c) { return c < 128; }))
        return model;
    const std::wstring name = L"model.bin", link = work + L"\\" + name;
    // The attributes belong to the file and not to the name: one that is read-only could not be removed without changing the
    // one of the user. Another disk needs a copy too.
    if (!file_exists(link) && ((GetFileAttributesW(model.c_str()) & FILE_ATTRIBUTE_READONLY) ||
                               !CreateHardLinkW(link.c_str(), model.c_str(), nullptr)))
        CopyFileW(model.c_str(), link.c_str(), TRUE);
    return name;
}

RunResult run_whisper(const Ready* items, size_t count, const Options& o, bool cuda, const std::wstring& work,
                      const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& line)
{
    // whisper reads its arguments in the code page of the system: only names without accents, from the work folder.
    std::vector<std::wstring> a = { L"-m", L"..\\..\\tools\\ggml-large-v3-turbo-q5_0.bin", L"-l", wide(o.language), L"-osrt", L"-pp",
                                    L"--vad", L"-vm", L"..\\..\\tools\\ggml-silero-v6.2.0.bin" };
    if (!o.model.empty())
        a[1] = model_argument(o.model, work);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const DWORD threads = si.dwNumberOfProcessors / 2;
    a.insert(a.end(), { L"-t", std::to_wstring(threads < 1 ? 1 : threads > 12 ? 12 : threads) });
    a.insert(a.end(), { L"-mc", L"0" }); // with the text before as context, it skips sentences that repeat
    if (!cuda)
        a.push_back(L"-ng");
    for (size_t i = 0; i < count; ++i)
        a.insert(a.end(), { L"-f", items[i].file(), L"-of", items[i].name });
    return run(engine_exe(cuda_package(o)), a, work, cancel, line);
}

// From the subtitles of whisper to the files of the user.
void finish(Ready& it, const std::string& srt, const std::string& language_line, const Options& o)
{
    Result& res = it.res;
    res.data.segments = parse_srt(srt);
    if (it.vorbis && !res.data.segments.empty())
        res.data.seconds = double(res.data.segments.back().end_ms) / 1000;
    res.text = plain_text(to_paragraphs(res.data.segments));
    if (res.text.empty()) {
        res.error = tr(L"No se encontró voz en el audio.", L"No speech was found in the audio.");
        return;
    }
    res.data.language = o.language == "auto" ? find_language(language_line) : o.language;
    const std::string model = utf8(o.model.empty() ? model_path() : o.model);
    res.data.model = model.substr(model.find_last_of("\\/") + 1);
    if (longest_repeat(res.data.segments) >= 4)
        warn(res, tr(L"Hay frases repetidas muchas veces: revisa esa parte, puede ser un error del modelo.",
                     L"Some sentences repeat many times: check that part, it may be a mistake of the model."));
    if (res.data.title.empty())
        res.data.title = "video";
    if (!save(out_dir(o), srt, res)) {
        res.error = tr(L"No se pudo guardar el resultado en la carpeta de salida.", L"The result could not be saved in the output folder.");
        return;
    }
    res.work_seconds = double(it.used) / 1000;
    res.ok = true;
}

// One sound: with the graphics card and, if it fails, with the processor.
void recognize(Ready& it, const Options& o, const std::wstring& work, const std::atomic<bool>& cancel, const Status& status)
{
    Result& res = it.res;
    const ULONGLONG begin = GetTickCount64();
    const std::wstring srt_path = work + L"\\" + it.name + L".srt";
    const bool cuda = use_cuda(o);
    RunResult r;
    bool gpu_failed = false;
    std::string language_line;
    for (int attempt = 0; attempt < 2 && !cancel; ++attempt) {
        res.gpu = false;
        const std::wstring what = working(cuda && !attempt);
        status(what, 0);
        DeleteFileW(srt_path.c_str());
        r = run_whisper(&it, 1, o, cuda && !attempt, work, cancel, [&](const std::string& l) {
            if (l.find("progress =") != std::string::npos)
                status(what, find_percent(l));
            else if (l.find("auto-detected language") != std::string::npos)
                language_line = l; // the start of a long output is not kept
            else if (l.find("using CUDA") != std::string::npos)
                res.gpu = true;
        });
        if ((r.started && r.code == 0 && file_exists(srt_path)) || !cuda)
            break;
        gpu_failed = true;
    }
    if (cancel) {
        res.error = tr(L"Cancelado.", L"Cancelled.");
        return;
    }
    std::string srt;
    if (!r.started || r.code != 0 || !read_file(srt_path, srt)) {
        save_log(r.output);
        res.error = tr(L"Whisper no pudo terminar. Detalle en ", L"Whisper could not finish. Details in ") + data_dir() + L"\\last-error.log";
        return;
    }
    if (gpu_failed) // if the CPU fails too, the problem is the file
        warn(res, tr(L"La GPU falló (puede faltar memoria de video): se usó la CPU.",
                     L"The GPU failed (it may lack video memory): the CPU was used."));
    it.used += GetTickCount64() - begin;
    finish(it, srt, language_line, o);
}

// Several sounds in one run, so the model is loaded once. Each one is saved as soon as it ends. If whisper stops,
// the ones that are left are done one by one: a bad file does not take the others with it.
void recognize_group(std::vector<Ready>& items, const Options& o, const std::wstring& work, const std::atomic<bool>& cancel,
                     const Batch& batch)
{
    const bool cuda = use_cuda(o);
    const std::wstring what = working(cuda);
    ULONGLONG begin = GetTickCount64();
    Ready* now = nullptr;
    bool gpu = false;
    std::string language_line;
    auto close = [&] { // whisper went on: the subtitles of the one that was running are whole
        std::string srt;
        if (now && read_file(work + L"\\" + now->name + L".srt", srt)) {
            now->used += GetTickCount64() - begin;
            now->res.gpu = gpu;
            finish(*now, srt, language_line, o);
            now->done = true;
            batch.end(now->index, now->res);
        }
        now = nullptr;
        language_line.clear();
        begin = GetTickCount64();
    };
    batch.status(what, 0);
    const RunResult r = run_whisper(items.data(), items.size(), o, cuda, work, cancel, [&](const std::string& l) {
        if (l.find("progress =") != std::string::npos) {
            batch.status(what, find_percent(l));
        } else if (l.find("auto-detected language") != std::string::npos) {
            language_line = l;
        } else if (l.find("using CUDA") != std::string::npos) {
            gpu = true;
        } else if (l.find("whisper_print_timings:") != std::string::npos) { // only after the last one
            close();
        } else if (l.find("processing '") != std::string::npos) {
            if (now)
                close();
            for (Ready& it : items)
                if (l.find("'" + utf8(it.file()) + "'") != std::string::npos)
                    now = &it;
        }
    });
    if (r.started && r.code == 0)
        close();
    bool logged = false;
    for (Ready& it : items) {
        if (it.done)
            continue;
        if (!cancel && !logged) {
            save_log(r.output);
            logged = true;
        }
        if (!cancel && &it == now)
            warn(it.res, tr(L"Whisper se interrumpió en este archivo: se repitió por separado.",
                            L"Whisper stopped in this file: it was done again by itself."));
        recognize(it, o, work, cancel, batch.status);
        batch.end(it.index, it.res);
        if (cancel)
            return;
    }
}
} // namespace

bool any_web(const std::vector<std::string>& inputs)
{
    for (const std::string& i : inputs)
        if (is_web_url(i))
            return true;
    return false;
}

Missing missing_tools(const Options& o, bool web)
{
    Missing m;
    auto add = [&](const wchar_t* name, int mb) {
        m.names += (m.names.empty() ? L"" : L", ") + std::wstring(name);
        m.megabytes += mb;
    };
    const Tool& engine = cuda_package(o) ? kCuda : kCpu;
    if (engine_exe(cuda_package(o)).empty())
        add(engine.name, engine.megabytes);
    if (o.model.empty() && !file_exists(model_path()))
        add(kModel.name, kModel.megabytes);
    if (!file_exists(vad_path()))
        add(kVad.name, kVad.megabytes);
    if (web && !file_exists(ytdlp_path()))
        add(L"yt-dlp", 24);
    if (web && deno_path().empty())
        add(kDeno.name, kDeno.megabytes);
    return m;
}

bool install_tools(const Options& o, bool web, const std::atomic<bool>& cancel, const Status& status, std::wstring& error)
{
    if (!make_dirs(tools())) {
        error = tr(L"No se puede escribir en la carpeta de la aplicación.", L"Cannot write in the folder of the program.");
        return false;
    }
    const bool cuda = cuda_package(o);
    return (!web || file_exists(ytdlp_path()) || get_ytdlp(cancel, status, error)) &&
           (!web || !deno_path().empty() || get_zip(kDeno, tools() + L"\\deno", cancel, status, error)) &&
           (file_exists(vad_path()) || get(kVad, vad_path(), cancel, status, error)) &&
           (!o.model.empty() || file_exists(model_path()) || get(kModel, model_path(), cancel, status, error)) &&
           (!engine_exe(cuda).empty() || get_zip(cuda ? kCuda : kCpu, engine_dir(cuda), cancel, status, error));
}

Result transcribe(const std::string& input, const Options& o, const std::atomic<bool>& cancel, const Status& status)
{
    const WorkDir work;
    Ready it;
    if (prepare(input, o, work.path, it, cancel, status))
        recognize(it, o, work.path, cancel, status);
    return it.res;
}

bool transcribe_all(const std::vector<std::string>& inputs, const Options& o, const std::atomic<bool>& cancel,
                    const Batch& batch, std::wstring& error)
{
    std::vector<std::string> list;
    std::vector<std::wstring> errors; // of each one of the list: an input that could not be read stays in it, and is told
    clean_old_work();
    for (const std::string& i : inputs) {
        std::wstring why;
        if (cancel || expand(i, o, list, cancel, batch.status, why)) {
            errors.resize(list.size());
            continue;
        }
        if (inputs.size() == 1) {
            error = why;
            return false;
        }
        list.push_back(i);
        errors.push_back(why);
    }
    if (cancel || list.empty() || !batch.items(list))
        return false;
    std::string done;
    if (list.size() > 1)
        read_file(out_dir(o) + L"\\transcripts.jsonl", done);
    auto is_done = [&](size_t i) { return done.find(",\"source\":" + json_quote(list[i]) + ",") != std::string::npos; };
    int refused = 0;
    bool visited = false;
    for (size_t i = 0; i < list.size() && !cancel;) {
        if (!errors[i].empty() || is_done(i)) {
            Result r;
            r.ok = r.skipped = errors[i].empty();
            r.error = errors[i];
            r.input = r.data.source = r.data.title = list[i];
            batch.begin(i);
            batch.end(i++, r);
            continue;
        }
        if (!is_web_url(list[i])) {
            // Groups that are not big: their sounds are in the disk at the same time, 110 MB for each hour.
            const WorkDir work;
            std::vector<Ready> group;
            for (double seconds = 0; i < list.size() && !cancel && group.size() < 20 && seconds < 3600 && !is_web_url(list[i]) &&
                                     errors[i].empty() && !is_done(i); ++i) {
                Ready it;
                it.index = i;
                it.name = std::to_wstring(group.size() + 1);
                batch.begin(i);
                if (prepare(list[i], o, work.path, it, cancel, batch.status)) {
                    seconds += it.res.data.seconds;
                    group.push_back(std::move(it));
                } else {
                    batch.end(i, it.res);
                }
            }
            if (group.size() == 1 && !cancel) {
                recognize(group[0], o, work.path, cancel, batch.status);
                batch.end(group[0].index, group[0].res);
            } else if (!group.empty() && !cancel) {
                recognize_group(group, o, work.path, cancel, batch);
            }
            refused = 0;
            continue;
        }
        batch.begin(i);
        if (visited) { // sites block who asks for many videos in a row
            batch.status(tr(L"Pausa para que el sitio no bloquee", L"Pause so that the site does not block"), -1);
            for (ULONGLONG end = GetTickCount64() + 5000 + GetTickCount64() % 5000; GetTickCount64() < end && !cancel;)
                Sleep(50);
        }
        visited = true;
        const Result r = transcribe(list[i], o, cancel, batch.status);
        batch.end(i++, r);
        refused = r.needs_session ? refused + 1 : 0;
        if (refused == 3) { // going on would only make the site block for longer
            error = tr(L"El sitio rechazó 3 videos seguidos: se detuvo el lote. Lo hecho no se repite al volver a empezar.",
                       L"The site refused 3 videos in a row: the batch stopped. What is done is not repeated next time.");
            return false;
        }
    }
    return true;
}
