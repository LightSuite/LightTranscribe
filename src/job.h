#pragma once
// From a link or a file to the text: tools, download, sound, whisper and result.
#include "core/text.h"
#include "platform/win.h"

enum class Session { None, Firefox, File };

struct Options {
    std::string language = "auto"; // code of whisper: es, en, pt...
    Session session = Session::None;
    std::wstring cookies;  // cookies.txt, with Session::File
    std::wstring out_dir;  // empty: Documents\LightTranscribe
    std::wstring model;    // empty: the one that the program downloads
    bool cpu = false;
};

struct Result {
    bool ok = false;
    bool skipped = false;       // it was already in transcripts.jsonl
    bool needs_session = false;
    std::wstring error, warning;
    std::string input;
    Transcript data;
    std::string text;           // clean, in paragraphs
    std::wstring md, srt;
    double work_seconds = 0;
    bool gpu = false;
};

using Status = std::function<void(const std::wstring& what, int percent)>; // -1: unknown

struct Missing {
    std::wstring names;
    int megabytes = 0;
};
Missing missing_tools(const Options& o, bool web);
bool install_tools(const Options& o, bool web, const std::atomic<bool>& cancel, const Status& status, std::wstring& error);
Result transcribe(const std::string& input, const Options& o, const std::atomic<bool>& cancel, const Status& status);

struct Batch {
    std::function<bool(const std::vector<std::string>&)> items; // the final list. False: do not start
    std::function<void(size_t)> begin;
    std::function<void(size_t, const Result&)> end; // as soon as it is saved: files go in groups, so not always in order
    Status status;
};
// Links, files, folders, lists and channels. One that fails does not stop the others, and in a list the ones
// that are already in transcripts.jsonl are not repeated. False if there was nothing to do.
bool transcribe_all(const std::vector<std::string>& inputs, const Options& o, const std::atomic<bool>& cancel,
                    const Batch& batch, std::wstring& error);
bool any_web(const std::vector<std::string>& inputs);
