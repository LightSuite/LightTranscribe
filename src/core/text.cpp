#include "core/text.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

static bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }

static std::string lower(std::string s)
{
    for (char& c : s)
        c = lower(c);
    return s;
}

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && blank(s[a]))
        ++a;
    while (b > a && blank(s[b - 1]))
        --b;
    return s.substr(a, b - a);
}

bool is_web_url(const std::string& s)
{
    const std::string l = lower(s.substr(0, 8));
    const size_t skip = l.compare(0, 8, "https://") == 0 ? 8 : l.compare(0, 7, "http://") == 0 ? 7 : 0;
    if (!skip || s.size() <= skip || s.size() > 4096)
        return false;
    for (unsigned char c : s)
        if (c <= 0x20 || c == 0x7F || c == '"')
            return false;
    const char first = s[skip];
    return first != '/' && first != '.' && first != ':' && first != '?' && first != '#';
}

std::vector<std::string> split_jobs(const std::string& text)
{
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos)
            end = text.size();
        std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        // Explorer's "Copy as path" adds quotes.
        if (line.size() >= 2 && line.front() == '"' && line.back() == '"')
            line = line.substr(1, line.size() - 2);
        bool seen = line.empty();
        for (const std::string& o : out)
            seen = seen || o == line;
        if (!seen)
            out.push_back(line);
    }
    return out;
}

std::string safe_file_name(const std::string& title)
{
    std::string out;
    for (unsigned char c : title) {
        if (c < 0x20 || c == 0x7F || strchr("<>:\"/\\|?*", c))
            c = ' ';
        if (c == ' ' && (out.empty() || out.back() == ' '))
            continue;
        out.push_back(char(c));
    }
    if (out.size() > 120) {
        size_t cut = 120;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80)
            --cut;
        out.resize(cut);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    if (out.empty())
        return "video";
    // CON, NUL, COM1... are devices, also with an extension.
    const std::string base = trim(lower(out.substr(0, out.find('.'))));
    const bool numbered = base.size() == 4 && base[3] >= '0' && base[3] <= '9' &&
                          (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0);
    if (numbered || base == "con" || base == "prn" || base == "aux" || base == "nul")
        out.insert(out.begin(), '_');
    return out;
}

static void put_utf8(std::string& out, unsigned cp)
{
    if (cp < 0x80) {
        out.push_back(char(cp));
    } else if (cp < 0x800) {
        out.push_back(char(0xC0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 63)));
    } else if (cp < 0x10000) {
        out.push_back(char(0xE0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 63)));
        out.push_back(char(0x80 | (cp & 63)));
    } else {
        out.push_back(char(0xF0 | (cp >> 18)));
        out.push_back(char(0x80 | ((cp >> 12) & 63)));
        out.push_back(char(0x80 | ((cp >> 6) & 63)));
        out.push_back(char(0x80 | (cp & 63)));
    }
}

static bool hex4(const std::string& s, size_t at, unsigned& v)
{
    if (at + 4 > s.size())
        return false;
    v = 0;
    for (size_t i = at; i < at + 4; ++i) {
        const char c = lower(s[i]);
        if (c >= '0' && c <= '9')
            v = v * 16 + unsigned(c - '0');
        else if (c >= 'a' && c <= 'f')
            v = v * 16 + unsigned(c - 'a' + 10);
        else
            return false;
    }
    return true;
}

bool json_unquote(const std::string& in, std::string& out)
{
    out.clear();
    const std::string s = trim(in);
    if (s.size() < 2 || s.front() != '"' || s.back() != '"')
        return false;
    for (size_t i = 1; i + 1 < s.size(); ++i) {
        if (s[i] == '"')
            return false;
        if (s[i] != '\\') {
            out.push_back(s[i]);
            continue;
        }
        if (++i + 1 >= s.size())
            return false;
        switch (s[i]) {
        case 'n': out.push_back('\n'); break;
        case 't': out.push_back('\t'); break;
        case 'r': out.push_back('\r'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case '"': case '\\': case '/': out.push_back(s[i]); break;
        case 'u': {
            unsigned cp = 0, low = 0;
            if (!hex4(s, i + 1, cp))
                return false;
            i += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 2 < s.size() && s[i + 1] == '\\' && s[i + 2] == 'u' &&
                hex4(s, i + 3, low) && low >= 0xDC00 && low < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                i += 6;
            } else if (cp >= 0xD800 && cp < 0xE000) {
                cp = 0xFFFD;
            }
            put_utf8(out, cp);
            break;
        }
        default: return false;
        }
    }
    return true;
}

std::string json_quote(const std::string& s)
{
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(char(c));
        } else if (c == '\n') {
            out += "\\n";
        } else if (c < 0x20) {
            char b[8];
            snprintf(b, sizeof b, "\\u%04x", c);
            out += b;
        } else {
            out.push_back(char(c));
        }
    }
    return out + "\"";
}

int find_percent(const std::string& line)
{
    const size_t at = line.find('%');
    if (at == std::string::npos)
        return -1;
    size_t a = at;
    while (a > 0 && ((line[a - 1] >= '0' && line[a - 1] <= '9') || line[a - 1] == '.'))
        --a;
    if (a == at)
        return -1;
    const int v = atoi(line.substr(a, at - a).c_str());
    return v < 0 ? -1 : v > 100 ? 100 : v;
}

static bool srt_time(const char* p, long long& ms)
{
    int h = 0, m = 0, s = 0, f = 0;
    if (sscanf(p, "%d:%d:%d,%d", &h, &m, &s, &f) != 4)
        return false;
    ms = ((h * 60LL + m) * 60 + s) * 1000 + f;
    return true;
}

std::vector<Segment> parse_srt(const std::string& srt)
{
    std::vector<Segment> out;
    bool inside = false;
    size_t pos = 0;
    while (pos < srt.size()) {
        size_t end = srt.find('\n', pos);
        if (end == std::string::npos)
            end = srt.size();
        std::string line = srt.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const size_t arrow = line.find(" --> ");
        Segment s;
        if (arrow != std::string::npos && srt_time(line.c_str(), s.start_ms) &&
            srt_time(line.c_str() + arrow + 5, s.end_ms)) {
            out.push_back(s);
            inside = true;
        } else if (line.empty()) {
            inside = false;
        } else if (inside) {
            out.back().text += line;
        }
    }
    return out;
}

static bool ends_sentence(const std::string& raw)
{
    const std::string s = trim(raw);
    if (s.empty())
        return false;
    if (strchr(".?!", s.back()))
        return true;
    for (const char* mark : { "。", "？", "！", "…" })
        if (s.size() >= 3 && s.compare(s.size() - 3, 3, mark) == 0)
            return true;
    return false;
}

std::vector<Paragraph> to_paragraphs(const std::vector<Segment>& segments)
{
    std::vector<Paragraph> out;
    Paragraph now;
    long long last_end = 0;
    auto flush = [&] {
        now.text = trim(now.text);
        if (!now.text.empty())
            out.push_back(now);
        now.text.clear();
    };
    for (const Segment& s : segments) {
        if (!now.text.empty() && ends_sentence(now.text) && (s.start_ms - last_end >= 2000 || now.text.size() >= 600))
            flush();
        if (now.text.size() >= 1500) // speech without punctuation
            flush();
        if (now.text.empty())
            now.start_ms = s.start_ms;
        now.text += s.text;
        last_end = s.end_ms;
    }
    flush();
    return out;
}

std::string plain_text(const std::vector<Paragraph>& paragraphs)
{
    std::string out;
    for (const Paragraph& p : paragraphs)
        out += (out.empty() ? "" : "\n\n") + p.text;
    return out;
}

std::string clock_text(long long ms)
{
    const long long s = ms / 1000;
    char b[48];
    snprintf(b, sizeof b, "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    return b;
}

std::string to_markdown(const Transcript& t)
{
    std::string out = "---\ntitle: " + json_quote(t.title) + "\nsource: " + json_quote(t.source) + "\n";
    if (!t.author.empty())
        out += "author: " + json_quote(t.author) + "\n";
    if (!t.date.empty())
        out += "date: " + t.date + "\n";
    out += "duration: " + json_quote(clock_text((long long)(t.seconds * 1000))) + "\nlanguage: " + json_quote(t.language) +
           "\nmodel: " + json_quote(t.model) + "\n---\n\n";
    for (const Paragraph& p : to_paragraphs(t.segments))
        out += "[" + clock_text(p.start_ms) + "] " + p.text + "\n\n";
    out.pop_back();
    return out;
}

std::string to_json_line(const Transcript& t)
{
    char b[96];
    std::string out = "{\"title\":" + json_quote(t.title) + ",\"source\":" + json_quote(t.source) +
                      ",\"author\":" + json_quote(t.author) + ",\"date\":" + json_quote(t.date);
    snprintf(b, sizeof b, ",\"seconds\":%lld", (long long)(t.seconds + 0.5));
    out += b;
    out += ",\"language\":" + json_quote(t.language) + ",\"model\":" + json_quote(t.model) +
           ",\"text\":" + json_quote(plain_text(to_paragraphs(t.segments))) + ",\"segments\":[";
    for (size_t i = 0; i < t.segments.size(); ++i) {
        const Segment& s = t.segments[i];
        snprintf(b, sizeof b, "%s{\"start\":%lld.%03lld,\"end\":%lld.%03lld,\"text\":", i ? "," : "", s.start_ms / 1000,
                 s.start_ms % 1000, s.end_ms / 1000, s.end_ms % 1000);
        out += b + json_quote(trim(s.text)) + "}";
    }
    return out + "]}\n";
}

std::string iso_date(const std::string& s)
{
    if (s.size() != 8 || s.find_first_not_of("0123456789") != std::string::npos)
        return std::string();
    return s.substr(0, 4) + "-" + s.substr(4, 2) + "-" + s.substr(6, 2);
}

bool is_collection_url(const std::string& url)
{
    if (!is_web_url(url))
        return false;
    const size_t host = url.find("//") + 2;
    const size_t slash = url.find('/', host);
    if (slash == std::string::npos)
        return false;
    const std::string h = lower(url.substr(host, slash - host));
    if (h != "youtube.com" && h != "www.youtube.com" && h != "m.youtube.com")
        return false;
    const std::string path = url.substr(slash);
    for (const char* p : { "/playlist?", "/@", "/channel/", "/c/", "/user/" })
        if (path.compare(0, strlen(p), p) == 0)
            return true;
    return false;
}

bool is_media_name(const std::string& file)
{
    const size_t dot = file.rfind('.');
    if (dot == std::string::npos)
        return false;
    const std::string e = lower(file.substr(dot + 1));
    for (const char* k : { "mp4", "m4v", "mov", "mkv", "webm", "avi", "wmv", "3gp", "ts", "m2ts", "mp3", "m4a", "aac",
                           "wav", "flac", "ogg", "opus", "wma" })
        if (e == k)
            return true;
    return false;
}

std::string find_language(const std::string& output)
{
    const char* mark = "auto-detected language: ";
    const size_t at = output.find(mark);
    if (at == std::string::npos)
        return std::string();
    size_t a = at + strlen(mark), b = a;
    while (b < output.size() && output[b] >= 'a' && output[b] <= 'z')
        ++b;
    return output.substr(a, b - a);
}

int longest_repeat(const std::vector<Segment>& segments)
{
    int best = 0, run = 0;
    std::string last;
    for (const Segment& s : segments) {
        const std::string t = trim(s.text);
        run = !t.empty() && t == last ? run + 1 : 1;
        last = t;
        if (run > best)
            best = run;
    }
    return best;
}

FetchError classify_fetch_error(const std::string& message)
{
    std::string m = lower(message);
    // "[site] id: message": the id may have any word or number inside.
    const size_t site = m.empty() || m[0] != '[' ? std::string::npos : m.find("] ");
    const size_t id = site == std::string::npos ? site : m.find(": ", site);
    if (id != std::string::npos && m.find(' ', site + 2) == id + 1)
        m.erase(0, id + 2);
    auto has = [&](const char* s) { return m.find(s) != std::string::npos; };
    if (has("could not copy") || has("failed to decrypt") || has("could not find firefox cookies"))
        return FetchError::CookiesLocked;
    if (has("unsupported url") || has("no video formats") || has("there is no video"))
        return FetchError::Unsupported;
    if (has("getaddrinfo") || has("timed out") || has("connection refused") || has("connection reset"))
        return FetchError::Network;
    if (has("login") || has("log in") || has("sign in") || has("cookies") || has("rate-limit") ||
        has("private video") || has("empty media response"))
        return FetchError::NeedsSession;
    if (has("unavailable") || has("removed") || has("http error 404") || has("not exist"))
        return FetchError::Unavailable;
    return FetchError::Other;
}

std::string find_sha256(const std::string& sums, const std::string& file)
{
    size_t pos = 0;
    while (pos < sums.size()) {
        size_t end = sums.find('\n', pos);
        if (end == std::string::npos)
            end = sums.size();
        const std::string line = trim(sums.substr(pos, end - pos));
        pos = end + 1;
        if (line.size() < 66 || line[64] != ' ')
            continue;
        std::string name = trim(line.substr(65));
        if (!name.empty() && name[0] == '*')
            name.erase(0, 1);
        if (name != file)
            continue;
        const std::string hash = lower(line.substr(0, 64));
        if (hash.find_first_not_of("0123456789abcdef") == std::string::npos)
            return hash;
    }
    return std::string();
}
