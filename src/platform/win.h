#pragma once
// Files, processes, downloads and sound of Windows.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

std::wstring wide(const std::string& s);
std::string utf8(const std::wstring& s);
bool is_spanish();
std::wstring full_path(const std::wstring& path);
inline const wchar_t* tr(const wchar_t* es, const wchar_t* en) { return is_spanish() ? es : en; }

std::wstring data_dir();      // %LOCALAPPDATA%\LightTranscribe
std::wstring documents_dir(); // Documents\LightTranscribe
bool make_dirs(const std::wstring& path);
bool file_exists(const std::wstring& path);
bool dir_exists(const std::wstring& path);
void remove_tree(const std::wstring& dir); // does not follow links
std::vector<std::wstring> list_files(const std::wstring& dir);
std::vector<std::wstring> list_dirs(const std::wstring& dir);
bool read_file(const std::wstring& path, std::string& out);
bool write_new_file(const std::wstring& path, const std::string& data); // fails if it exists
bool append_file(const std::wstring& path, const std::string& data);
double file_age_hours(const std::wstring& path);
std::wstring find_in_path(const wchar_t* exe); // never the current folder

struct RunResult {
    bool started = false;
    DWORD code = 1;
    std::string output; // the last 64 KB
};
// Runs without a window. The process and its children end if the program closes or `cancel` is set.
// Its temporary files go to `cwd`: yt-dlp leaves 29 MB there when it is stopped.
RunResult run(const std::wstring& exe, const std::vector<std::wstring>& args, const std::wstring& cwd,
              const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& line);

using Progress = std::function<void(int percent)>;
// HTTPS only. Continues a download that was cut. The file appears only if its SHA-256 is right.
bool download(const std::wstring& url, const std::wstring& dest, const std::string& sha256,
              const std::atomic<bool>& cancel, const Progress& progress, std::wstring& error);
bool download_text(const std::wstring& url, std::string& out, const std::atomic<bool>& cancel, std::wstring& error);

enum class OggKind { No, Opus, Vorbis };
OggKind ogg_kind(const std::wstring& path);

// Any sound or video that Windows can open, to a WAV of 16 kHz, 16 bits, one channel.
bool decode_to_wav(const std::wstring& in, const std::wstring& out, double& seconds,
                   const std::atomic<bool>& cancel, const Progress& progress, std::wstring& error);
