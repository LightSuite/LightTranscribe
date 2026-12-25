#pragma once
// Text rules of LightTranscribe. No Windows calls: tested without a window.
#include <string>
#include <vector>

struct Segment {
    long long start_ms = 0;
    long long end_ms = 0;
    std::string text; // UTF-8, as whisper wrote it (a leading space separates words)
};

struct Paragraph {
    long long start_ms = 0;
    std::string text;
};

// What is saved of each video.
struct Transcript {
    std::string title, source, author, date, language, model; // date: YYYY-MM-DD or empty
    double seconds = 0;
    std::vector<Segment> segments;
};

enum class FetchError { Other, NeedsSession, Unsupported, Unavailable, Network, CookiesLocked };

std::string trim(const std::string& s);
// Only http and https, with a host and no spaces or control characters.
bool is_web_url(const std::string& s);
// One job per line, without blanks or repeated lines.
std::vector<std::string> split_jobs(const std::string& text);
// A valid Windows file name (UTF-8, no extension) made from a title. Never empty.
std::string safe_file_name(const std::string& title);
// Reads a JSON string with its quotes. False if it is not one.
bool json_unquote(const std::string& in, std::string& out);
std::string json_quote(const std::string& s);
// First percentage in the text (0..100), or -1.
int find_percent(const std::string& line);
std::vector<Segment> parse_srt(const std::string& srt);
// Readable paragraphs: a new one after a pause, or at the end of a sentence once it is long.
std::vector<Paragraph> to_paragraphs(const std::vector<Segment>& segments);
std::string plain_text(const std::vector<Paragraph>& paragraphs);
std::string clock_text(long long ms); // 0:01:05
// Markdown with the data of the video on top (YAML) and the time of each paragraph.
std::string to_markdown(const Transcript& t);
// One line of JSON with everything: data, whole text and segments in seconds.
std::string to_json_line(const Transcript& t);
// "20261225" to "2026-12-25". Empty if it is not a date.
std::string iso_date(const std::string& s);
// A list, a channel or a profile of YouTube: many videos in one link.
bool is_collection_url(const std::string& url);
bool is_media_name(const std::string& file);
// "auto-detected language: es (p = 0.99)" to "es".
std::string find_language(const std::string& output);
// Longest run of equal consecutive segments: the usual sign of a loop of the model.
int longest_repeat(const std::vector<Segment>& segments);
FetchError classify_fetch_error(const std::string& message);
// Hash of `file` in a SHA2-256SUMS list, in lower case. Empty if it is not there.
std::string find_sha256(const std::string& sums, const std::string& file);
